#include "attacks.hpp"
#include "time_management.hpp"
#include "tools/misc.hpp"
#include "uci.hpp"

#include <stdexcept>
#include <type_traits>

namespace {
void require(bool passed, const char *message) {
    if (!passed) {throw std::runtime_error(message);}
}

Board load(const char *fen) {
    Board board;
    require(board.set_fen(fen), fen);
    return board;
}

void play(Board &board, const char *notation) {
    for (auto move : board.generate_psuedolegal_moves()) {
        if (to_uci(move) == notation) {
            board.push(move);
            require(!board.in_check(board.turn ^ 1), notation);
            return;
        }
    }
    throw std::runtime_error(notation);
}

void test_hashing() {
    auto board = load("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    const U64 start = board.zobrist_hash;
    play(board, "e1g1");
    require(board.zobrist_hash == load("r3k2r/8/8/8/8/8/8/R4RK1 b kq - 1 1").zobrist_hash,
            "kingside castle must match its FEN hash");
    board.pop();
    require(board.zobrist_hash == start, "undo must restore the castling hash");
    play(board, "e1c1");
    require(board.zobrist_hash == load("r3k2r/8/8/8/8/8/8/2KR3R b kq - 1 1").zobrist_hash,
            "queenside castle must match its FEN hash");
    play(board, "e8g8");
    require(board.zobrist_hash == load("r4rk1/8/8/8/8/8/8/2KR3R w - - 2 2").zobrist_hash,
            "black castling must clear black castling keys");

    board = load("4k1n1/8/8/8/8/8/8/R3K1NR w KQ - 0 1");
    for (auto move : {"g1f3", "g8f6", "f3g1", "f6g8", "e1e2", "g8f6", "e2e1", "f6g8"}) {
        play(board, move);
    }
    require(!board.is_repetition(), "positions with different castling rights cannot repeat");

    board = load(UCI::STARTING_FEN.c_str());
    play(board, "e2e4");
    require(board.ep_square == NO_SQ, "a double push without a capturer must not set en passant");
    for (int i = 0; i < 2; ++i) {
        for (auto move : {"g8f6", "g1f3", "f6g8", "f3g1"}) {play(board, move);}
    }
    require(board.is_repetition(), "an uncapturable en passant target must not prevent repetition");

    board = load("k7/3p4/8/4P3/8/8/8/4K3 b - - 0 1");
    play(board, "d7d5");
    require(board.zobrist_hash == load("k7/8/8/3pP3/8/8/8/4K3 w - d6 0 2").zobrist_hash,
            "a capturable double push must add the same en passant key as its FEN");

    board = load("k3r3/8/8/3pP3/8/8/8/4K3 w - d6 0 2");
    require(board.zobrist_hash == load("k3r3/8/8/3pP3/8/8/8/4K3 w - - 0 2").zobrist_hash,
            "a pinned pawn must not add an en passant key");
    board = load("k7/8/8/3pP3/4K3/8/8/8 w - d6 0 2");
    require(board.ep_square != NO_SQ && board.in_check(WHITE),
            "en passant can remove the checking pawn");

    board = load("k7/8/8/3pP3/8/8/8/4K3 w - d6 0 2");
    const U64 ep_hash = board.zobrist_hash;
    require(ep_hash != load("k7/8/8/3pP3/8/8/8/4K3 w - - 0 2").zobrist_hash,
            "a legal en passant capture must affect the hash");
    board.push_null();
    require(board.zobrist_hash == load("k7/8/8/3pP3/8/8/8/4K3 b - - 0 2").zobrist_hash,
            "a null move must clear the en passant key");
    board.pop_null();
    require(board.zobrist_hash == ep_hash, "undo must restore the original en passant key");
}

void test_fen_and_pawns() {
    auto board = load("4k3/8/8/8/4P3/8/8/4K3 w - -");
    const U64 key = board.zobrist_hash;
    require(!board.set_fen("4k3/8/8/8/8/8/8/4K3 w - - invalid 1"), "invalid clock accepted");
    require(!board.set_fen("4k3/8/8/8/8/8/8/8K w - - 0 1"), "oversized rank accepted");
    require(!board.set_fen("4k3/44/8/8/8/8/8/4K3 w - - 0 1"), "consecutive rank digits accepted");
    require(!board.set_fen("4k3/8/8/8/8/8/8/8 w - - 0 1"), "missing king accepted");
    require(!board.set_fen("4k3/8/8/8/8/8/8/4K3 w K - 0 1"), "missing castling rook accepted");
    require(board.zobrist_hash == key, "invalid FEN must preserve the board");
    require(!board.is_doubled_pawn(36, WHITE), "a lone pawn is not doubled");
    board = load("4k3/8/8/8/4P3/4P3/8/4K3 w - -");
    require(board.is_doubled_pawn(36, WHITE) && board.is_doubled_pawn(44, WHITE),
            "both same-file pawns must be detected");
    require(Tuner::read_txt_file(0).empty(), "zero tuning positions requested");
    const auto samples = Tuner::read_txt_file(1);
    require(samples.size() == 1 && board.set_fen(samples.front().fen),
            "one tuning position must return one readable EPD");
}

void test_pair_evaluation() {
    using PairEval::Rank;
    const auto weight = [](int side, int type, int square, int factor) {
        return ((17 * square + 43 * type + 61 * side + 113 * (factor + 1) * (square + type + 1)) % 501 - 250) / 3;
    };
    std::ostringstream weights;
    for (int side = WHITE; side <= BLACK; ++side) {
        for (int type = PAWN_I; type <= KING_I; ++type) {
            for (int square = 0; square < 64; ++square) {
                for (int i = 0; i < Rank; ++i) {weights << weight(side, type, square, i) << ' ';}
            }
        }
    }
    std::istringstream input("INTELLECT_FM8_V2\n" + weights.str());
    PairEval::Model model;
    require(model.load(input), "valid factor weights");
    require(!model.classic_base, "the material-based model must remain selectable");
    std::istringstream truncated("INTELLECT_FM8_V2\n100 100");
    require(!model.load(truncated), "truncated factor weights accepted");

    // Count pairs explicitly so this does not share the incremental formula.
    const auto verify = [&](const Board &board) {
        struct Occupant {int side, type, square;};
        std::vector<Occupant> pieces;
        int material = 0;
        for (int side = WHITE; side <= BLACK; ++side) {
            for (int type = PAWN_I; type <= KING_I; ++type) {
                U64 remaining = board.piece_boards[side][type];
                while (remaining) {
                    pieces.push_back({side, type, pop_lsb(&remaining)});
                    material += (side == WHITE ? 1 : -1) * PairEval::Material[type];
                }
            }
        }
        int64_t white = 0;
        for (size_t a = 0; a < pieces.size(); ++a) {
            for (size_t b = 0; b < a; ++b) {
                const auto [c, p, s] = pieces[a];
                const auto [d, q, t] = pieces[b];
                for (int i = 0; i < Rank; ++i) {
                    white += weight(c, p, s, i) * weight(d, q, t, i);
                    white -= weight(c ^ 1, p, s ^ 56, i) * weight(d ^ 1, q, t ^ 56, i);
                }
            }
        }
        const int correction = static_cast<int>(white / (PairEval::Scale * PairEval::Scale));
        const int score = material + std::clamp(correction, -PairEval::MaxCorrection, PairEval::MaxCorrection);
        require(board.has_pair_model() && board.pair_score() == (board.turn == WHITE ? score : -score),
                "incremental score differs from explicit piece pairs");
    };

    Board board;
    board.set_pair_model(&model);
    const auto check_line = [&](const char *fen, std::initializer_list<const char *> moves) {
        require(board.set_fen(fen), fen);
        verify(board);
        for (auto move : moves) {
            play(board, move);
            verify(board);
        }
        board.push_null();
        verify(board);
        board.pop_null();
        verify(board);
        for (size_t i = 0; i < moves.size(); ++i) {
            board.pop();
            verify(board);
        }
    };
    check_line(UCI::STARTING_FEN.c_str(), {"e2e4", "d7d5", "e4d5", "g8f6"});
    check_line("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", {"e1g1", "e8c8"});
    check_line("k7/3p4/8/4P3/8/8/8/4K3 b - - 0 1", {"d7d5", "e5d6"});
    check_line("1r5k/P7/8/8/8/8/8/4K3 w - - 0 1", {"a7b8n"});
    check_line("7k/P7/8/8/8/8/8/4K3 w - - 0 1", {"a7a8q"});
    require(!board.set_fen("invalid"), "invalid FEN accepted");
    verify(board);

    PairEval::State large;
    large.material = PairEval::Material[ROOK_I];
    large.sums[0] = 3000;
    require(large.white_score() == large.material + PairEval::MaxCorrection, "cap positive corrections");
    large.sums[0] = 0;
    large.sums[Rank] = 3000;
    require(large.white_score() == large.material - PairEval::MaxCorrection, "cap negative corrections");
    require(large.white_score(25) == large.material - 30, "scale the bounded correction");
    require(large.white_score(0) == large.material, "the scale must leave material intact");

    board.set_pair_model(nullptr);
    require(!board.has_pair_model(), "disabling FM8 must restore classic evaluation");

    PairEval::Model hybrid;
    std::istringstream hybrid_input("INTELLECT_FM8_HYBRID_V1\n" + weights.str());
    require(hybrid.load(hybrid_input) && hybrid.classic_base, "valid hybrid factor weights");
    Engine engine(0);
    engine.init_eval();
    board = load("r3k2r/ppp3p1/8/4P2p/2B5/5N2/PP3PPP/R3K2R b KQkq - 0 1");
    const int classic = engine.evaluation(board);
    board.set_pair_model(&hybrid);
    const int correction = -board.white_pair_correction();
    require(correction != 0 && engine.evaluation(board) == classic + correction,
            "the hybrid must add its correction to the full classic base");
}

void test_quiescence_moves() {
    auto board = load("1r5k/P7/8/3pP3/8/8/8/4K3 w - d6 0 1");
    auto expected = board.generate_psuedolegal_moves();
    expected.erase(std::remove_if(expected.begin(), expected.end(), [](const Moves &move) {
        return !move.is_capture() && move.promoted == PAWN_I;
    }), expected.end());
    require(expected.size() == 9 && board.generate_tactical_moves() == expected,
            "tactical generation must preserve en passant and every promotion in order");

    board = load("8/8/2bb4/8/8/8/5kP1/7K w - - 0 1");
    require(!board.has_legal_move(), "a pinned pawn push must not mask stalemate");
    board = load("8/8/3b4/8/8/8/5k2/1N5K w - - 0 1");
    require(board.has_legal_move(), "a quiet knight move must prevent stalemate");
}

void test_exchange_evaluation() {
    Engine engine(0);
    const auto wins_exchange = [&](const char *fen, const char *notation) {
        auto board = load(fen);
        for (auto move : board.generate_tactical_moves()) {
            if (to_uci(move) == notation) {return engine.see(board, move, 0);}
        }
        throw std::runtime_error(notation);
    };
    require(wins_exchange("4k3/4n3/8/3p4/8/8/8/3QR2K w - - 0 1", "d1d5"),
            "a pinned knight must not defend d5");
    require(!wins_exchange("5k2/4n3/8/3p4/8/8/8/3QR2K w - - 0 1", "d1d5"),
            "the unpinned knight can recapture on d5");
    require(!wins_exchange("4k3/4r3/4p3/3Q4/8/8/8/4R2K w - - 0 1", "d5e6"),
            "a rook can recapture along the pin while shielding its king");
}

void test_time_management() {
    TimeManagement stable(4000, 150, 35);
    require(!stable.finish_iteration(4, false, {}, 25), "an early iteration should continue");
    require(!stable.finish_iteration(5, true, 6, 55), "one stable iteration should continue");
    require(stable.finish_iteration(6, true, 7, 110), "a stable search can bank clock time");

    TimeManagement unstable(4000, 150, 35);
    require(!unstable.finish_iteration(6, false, 60, 150), "a falling score can use the reserve");
    require(unstable.finish_iteration(7, true, 5, 225), "the reserve has a bounded target");
    require(unstable.hard_time() == 300, "the hard deadline must cap the nominal reserve");

    TimeManagement uncertain(4000, 150, 35);
    require(uncertain.finish_iteration(6, false, 20, 150), "a small score drop must not request the reserve");
    require(TimeManagement(0, 0, 35).hard_time() == 0, "an expired clock has no reserve");
    require(TimeManagement(475, 0, 35).hard_time() > 0, "a short clock can still search");
    require(TimeManagement(90, 80, 1).hard_time() <= 90, "the deadline must fit the available clock");
}

void test_tt_move_encoding() {
    TTEntry entry;
    require(entry.ordering_move() == Moves{}, "an empty TT entry must have no move");
    const Moves double_push(52, 36, PAWN_I, DOUBLE_PAWN_F);
    entry.packed_move = TTEntry::encode_move(double_push);
    require(entry.ordering_move() == double_push, "a packed TT move must preserve both squares");
    for (int piece : {QUEEN_I, ROOK_I, BISHOP_I, KNIGHT_I}) {
        const Moves promotion(8, 1, PAWN_I, PROMOTE_CAP_F, piece);
        entry.packed_move = TTEntry::encode_move(promotion);
        require(entry.ordering_move() == promotion, "a packed TT move must preserve the promotion");
    }
}

void test_search() {
    Engine engine(1);
    engine.init_eval();
    engine.reset();
    engine.start_time = steady_clock::now();
    engine.time_for_move = MAX_TIME;

    auto board = load("7k/5K2/7B/5B2/8/8/8/8 w - - 0 1");
    require(!engine.is_insufficient(board), "opposite-colored bishops can mate");
    require(engine.negamax(board, -MAX_V, MAX_V, 1) == MATE_V - 1,
            "the two-bishop mate must be found");
    require(!engine.is_insufficient(load("7k/8/8/8/8/8/5NN1/K7 w - - 0 1")),
            "two knights can reach a mating position");
    require(engine.is_insufficient(load("4kb2/8/8/8/8/8/8/2B1K3 w - - 0 1")),
            "bishops confined to the same color cannot mate");

    board = load("7k/5K2/6Q1/8/8/8/8/8 b - - 0 1");
    require(engine.quiesce(board, -MAX_V, MAX_V, 8, 0) == DRAW_V, "stalemate at the horizon");
    board = load("4k3/8/8/8/8/8/7p/1K6 b - - 0 1");
    require(engine.quiesce(board, -MAX_V, MAX_V, 8, 0) > engine.evaluation(board) + 400,
            "quiescence must consider a quiet promotion");
    board = load("7k/8/8/8/8/8/8/K6R b - - 0 1");
    const uint64_t before = engine.nodes;
    engine.quiesce(board, -MAX_V, MAX_V, 0, 0);
    require(engine.nodes > before + 1, "a checked quiescence node must search quiet evasions");
    board = load("7k/4N2R/5K2/8/8/8/P7/8 b - - 100 1");
    require(engine.negamax(board, -MAX_V, MAX_V, 1) == DRAW_V, "a checked side can claim a draw");
    board = load("7k/5KQ1/8/8/8/8/8/8 b - - 100 1");
    require(engine.negamax(board, -MAX_V, MAX_V, 1) == -MATE_V, "mate precedes a draw claim");

    engine.reset();
    board = load("7k/5K2/6Q1/8/8/8/8/8 w - - 0 1");
    const int first = engine.negamax(board, -MAX_V, MAX_V, 1, 1);
    require(first == MATE_V - 2, "mate score at the first ply");
    require(engine.negamax(board, first - 1, first, 1, 5) == MATE_V - 6,
            "a cached mate must use the current ply");
    engine.reset();
    const uint64_t before_stale_mate = engine.nodes;
    require(engine.negamax(board, first - 1, first, 1, 5) == MATE_V - 6 &&
            engine.nodes > before_stale_mate + 1,
            "a previous search's mate entry must not cause a cutoff");

    engine.reset();
    board = load("4k3/8/8/8/8/8/R7/K7 w - - 0 1");
    require(engine.negamax(board, -MAX_V, MAX_V, 1, 1) > 0, "rook ending with a fresh clock");
    board = load("4k3/8/8/8/8/8/R7/K7 w - - 99 1");
    require(engine.negamax(board, -1, 0, 1, 1) == DRAW_V,
            "a cached score must not cross halfmove clocks");
    require(engine.quiesce(board, -MAX_V, MAX_V, 8, 0) == DRAW_V,
            "quiescence must recognize a quiet move into a 50-move draw");
}
}

int main() {
    static_assert(std::is_same_v<decltype(UCI::perft(1)), uint64_t>);
    Attacks::init();
    test_hashing();
    test_fen_and_pawns();
    test_pair_evaluation();
    test_quiescence_moves();
    test_exchange_evaluation();
    test_time_management();
    test_tt_move_encoding();
    test_search();
    std::cout << "Engine regressions passed\n";
}
