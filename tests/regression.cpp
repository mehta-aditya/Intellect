#include "attacks.hpp"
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
    test_search();
    std::cout << "Engine regressions passed\n";
}
