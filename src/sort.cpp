#include "engine.hpp"
#include "eval.hpp"
#include "attacks.hpp"
#include <array>

enum ORDER {
    CAPTURE_O = 4000 + MAX_HISTORY_V,
    PROMOTION_O = 3500 + MAX_HISTORY_V,
    KILLER_O = 3500 + MAX_HISTORY_V, 
    COUNTERMOVE_O = 10,
    TT_O = 5000 + MAX_HISTORY_V,
    PV_O = 6000 + MAX_HISTORY_V,
    SEE_O = 1000 //not a bonus as this is subtracted if SEE is negative
};
//table used to compute move ordering for captures
constexpr int MVV_LVA_TABLE[6][6] = {
    {15, 14, 13, 12, 11, 10},  //victim P, attacker P, N, B, R, Q, K
    {25, 24, 23, 22, 21, 20},  //victim N, attacker P, N, B, R, Q, K
    {35, 34, 33, 32, 31, 30},  //victim B, attacker P, N, B, R, Q, K
    {45, 44, 43, 42, 41, 40},  //victim R, attacker P, N, B, R, Q, K
    {55, 54, 53, 52, 51, 50},  //victim Q, attacker P, N, B, R, Q, K
    {100, 100, 100, 100, 100, 100} //victim K, attacker P, N, B, R, Q, K
}; 

//score moves for negamax movegen
void Engine::score_moves(Board &board, vector<Moves> &moves, Moves tt_move, int ply, Moves prev_move = Moves()){
    for (Moves &move : moves) {
        move.order = 0;
        if (move == pv[0][ply]) {move.order = PV_O;}
        else if (move == tt_move) {move.order = TT_O;} //*needs more testing
        else if (move.flag == CAPTURE_F || move.flag == EN_PASSANT_F) {
            move.captured = move.flag == EN_PASSANT_F ? PAWN_I : board.piece_at(move.to_square, board.turn^1);
            move.order = (CAPTURE_O + MVV_LVA_TABLE[move.captured][move.piece]);
            }
        else if (move == killers[0][ply]) {move.order = KILLER_O;}
        else if (move == killers[1][ply]) {move.order = KILLER_O-1;}
        else {
            if (move.flag == NO_FLAG || move.flag == DOUBLE_PAWN_F) {move.order = history[board.turn][move.piece][move.to_square];}
            else if (move.flag == PROMOTE_F) {move.order = PROMOTION_O + PIECE_VALUES[move.promoted];}
            else if (move.flag == PROMOTE_CAP_F) {
                move.captured = board.piece_at(move.to_square, board.turn^1);
                move.order = PROMOTION_O + PIECE_VALUES[move.promoted] + MVV_LVA_TABLE[move.captured][move.piece];
            }
            //give countermove bonus
            if (prev_move.from_square != NO_SQ && prev_move.to_square != NO_SQ &&
                countermoves[board.turn][prev_move.from_square][prev_move.to_square] == move) {move.order += COUNTERMOVE_O;}
        }
    }
}

void Engine::rank_first_quiet(const Board &board, vector<Moves> &moves, size_t first,
                             int depth, int eval_gap, const Moves &previous) {
    // Logistic regression weights fitted to Intellect's full-depth cutoff probes.
    constexpr std::array<float, 12> weights = {
        7.755839318e-01f, 1.244700104e-01f, -9.962393711e-01f, 6.568092386e-01f,
        -3.110967723e-03f, 1.739056008e+00f, 7.150523772e-01f, -4.245985449e-01f,
        4.789851513e-01f, -8.493109300e-01f, 7.462696795e+00f, 1.119941680e+00f
    };
    const int side = board.turn;
    const U64 enemy_pawns = board.piece_boards[side ^ 1][PAWN_I];
    const bool has_counter = previous.from_square != NO_SQ && previous.to_square != NO_SQ;
    const auto score = [&](const Moves &move) {
        const int from = flip_board[side][move.from_square];
        const int to = flip_board[side][move.to_square];
        const int move_history = history[side][move.piece][move.to_square];
        const bool counter = has_counter &&
            countermoves[side][previous.from_square][previous.to_square] == move;
        const std::array<float, 12> features = {
            (MG_PST_VALUES[move.piece][to] - MG_PST_VALUES[move.piece][from]) / 64.0f,
            (EG_PST_VALUES[move.piece][to] - EG_PST_VALUES[move.piece][from]) / 64.0f,
            float(bool(Attacks::PAWN_ATTACKS[side][move.to_square] & enemy_pawns)),
            float(bool(Attacks::PAWN_ATTACKS[side][move.from_square] & enemy_pawns)),
            float(previous.to_square != NO_SQ && (previous.to_square & 7) == (move.to_square & 7)),
            move_history / (128.0f + move_history),
            float(counter),
            move.piece == KING_I ? 0.0f : PIECE_VALUES[move.piece] / 1000.0f,
            (from / 8 - to / 8) / 7.0f,
            float(previous.is_capture()),
            std::clamp(eval_gap, -512, 512) / 512.0f,
            std::min(depth, 12) / 12.0f,
        };
        float value = 0.0f;
        for (size_t i = 0; i < features.size(); ++i) {value += features[i] * weights[i];}
        return value;
    };

    size_t best = first;
    float best_score = score(moves[first]);
    for (size_t index = first + 1; index < moves.size(); ++index) {
        const float value = score(moves[index]);
        if (value > best_score) {
            best = index;
            best_score = value;
        }
    }
    std::rotate(moves.begin() + first, moves.begin() + best, moves.begin() + best + 1);
}

//score moves for quiesce movegen
void Engine::score_quiesce_moves(Board &board, vector<Moves> &moves, Moves tt_move) {
    for (Moves &move : moves) {
        if (move == tt_move) {move.order = TT_O;}
        else if (move.flag == CAPTURE_F || move.flag == EN_PASSANT_F) {
            move.captured = move.flag == EN_PASSANT_F ? PAWN_I : board.piece_at(move.to_square, board.turn^1);
            move.order = (CAPTURE_O + MVV_LVA_TABLE[move.captured][move.piece]);
        }
        else if (move.flag == PROMOTE_CAP_F) {
            move.captured = board.piece_at(move.to_square, board.turn^1);
            move.order = PROMOTION_O + PIECE_VALUES[move.promoted] + MVV_LVA_TABLE[move.captured][move.piece];
        }
        else if (move.flag == PROMOTE_F) {
            move.order = PROMOTION_O + PIECE_VALUES[move.promoted];
        }
    }
}

// Static exchange evaluation used to prune captures in quiescence.
bool Engine::see(Board &board, Moves move, int threshold){
    if (move.flag == EN_PASSANT_F) {return true;}
    int color = board.turn^1;
    int value = PIECE_VALUES[board.piece_list[color][move.to_square]];
    if (move.flag == PROMOTE_CAP_F) {value += PIECE_VALUES[move.promoted] - PIECE_VALUES[move.piece];}
    value -= threshold;
    if (value < 0) {return false;}
    value -= PIECE_VALUES[move.piece];
    if (value >= 0) {return true;}
    const U64 target = SQUARES_BB[move.to_square];
    U64 blockers = ((board.piece_co[WHITE] | board.piece_co[BLACK]) ^
                    SQUARES_BB[move.from_square]) | target;
    U64 attack_board = (board.attackers_to(move.to_square, board.turn, blockers) |
                        board.attackers_to(move.to_square, color, blockers)) & blockers;
    const U64 queens = board.piece_boards[WHITE][QUEEN_I] | board.piece_boards[BLACK][QUEEN_I];
    const U64 diag_pieces = queens | board.piece_boards[WHITE][BISHOP_I] | board.piece_boards[BLACK][BISHOP_I];
    const U64 line_pieces = queens | board.piece_boards[WHITE][ROOK_I] | board.piece_boards[BLACK][ROOK_I];
    const int king_squares[2] = {get_lsb(board.piece_boards[WHITE][KING_I]),
                                 get_lsb(board.piece_boards[BLACK][KING_I])};

    while (const U64 attackers = attack_board & board.piece_co[color]) {
        int recapturer = NO_PIECE;
        for (int piece = PAWN_I; piece <= KING_I && recapturer == NO_PIECE; ++piece) {
            U64 candidates = attackers & board.piece_boards[color][piece];
            const int king = piece == KING_I ? move.to_square : king_squares[color];
            while (candidates) {
                const U64 after_capture = blockers ^ SQUARES_BB[pop_lsb(&candidates)];
                // The capture removes the enemy on the target. Other removed pieces
                // still appear in the original piece bitboards, so mask by occupancy.
                if (board.attackers_to(king, color ^ 1, after_capture) & after_capture & ~target) {
                    continue;
                }
                blockers = after_capture;
                recapturer = piece;
                break;
            }
        }
        if (recapturer == NO_PIECE) {break;}
        color ^= 1;
        value = -value - 1 - PIECE_VALUES[recapturer];
        if (value >= 0 || recapturer == KING_I) {break;}

        if (recapturer == PAWN_I || recapturer == BISHOP_I || recapturer == QUEEN_I) {
            attack_board |= Attacks::get_diag_attacks(move.to_square, blockers) & diag_pieces;
        }
        if (recapturer == ROOK_I || recapturer == QUEEN_I) {
            attack_board |= Attacks::get_line_attacks(move.to_square, blockers) & line_pieces;
        }
        attack_board &= blockers;
    }
    return board.turn != color;
}
