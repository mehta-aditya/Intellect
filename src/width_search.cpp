#include "engine.hpp"
#include "attacks.hpp"
#include "protocol.hpp"
#include <array>
#include <queue>

namespace {
constexpr int PROBE_DEPTH = 4;
constexpr int FEATURE_COUNT = 6;

enum TacticalFeature {
    CHECKED_KING,
    PINNED_DEFENDER,
    NO_KING_ESCAPE,
    ONE_KING_ESCAPE,
    LOOSE_MINOR,
    LOOSE_MAJOR
};

unsigned tactical_features(Board &board, int target) {
    const int opponent = target ^ 1;
    const U64 occupied = board.piece_co[WHITE] | board.piece_co[BLACK];
    const int king = get_lsb(board.piece_boards[target][KING_I]);
    const U64 bishops = board.piece_boards[opponent][BISHOP_I] |
                        board.piece_boards[opponent][QUEEN_I];
    const U64 rooks = board.piece_boards[opponent][ROOK_I] |
                      board.piece_boards[opponent][QUEEN_I];
    const U64 diagonals = Attacks::get_diag_attacks(king, occupied);
    const U64 lines = Attacks::get_line_attacks(king, occupied);
    const U64 diagonal_xray = Attacks::get_diag_attacks(king, occupied & ~(diagonals & board.piece_co[target]));
    const U64 line_xray = Attacks::get_line_attacks(king, occupied & ~(lines & board.piece_co[target]));
    unsigned features = unsigned(board.attackers_to(king, opponent, occupied) != 0) << CHECKED_KING;
    if (((diagonal_xray & ~diagonals) & bishops) || ((line_xray & ~lines) & rooks)) {
        features |= 1U << PINNED_DEFENDER;
    }

    // Count safe empty neighbors, a cheap proxy for king escape space.
    const U64 without_king = occupied & ~SQUARES_BB[king];
    U64 neighbors = Attacks::KING_ATTACKS[king] & ~occupied;
    int escapes = 0;
    while (neighbors && escapes < 2) {
        const int square = pop_lsb(&neighbors);
        escapes += board.attackers_to(square, opponent, without_king) == 0;
    }
    if (escapes == 0) {features |= 1U << NO_KING_ESCAPE;}
    if (escapes == 1) {features |= 1U << ONE_KING_ESCAPE;}

    for (int type = KNIGHT_I; type <= QUEEN_I; ++type) {
        const unsigned feature = 1U << (type <= BISHOP_I ? LOOSE_MINOR : LOOSE_MAJOR);
        if (features & feature) {continue;}
        U64 pieces = board.piece_boards[target][type];
        while (pieces) {
            const int square = pop_lsb(&pieces);
            if (board.attackers_to(square, opponent, occupied) &&
                !board.attackers_to(square, target, occupied)) {
                features |= feature;
                break;
            }
        }
    }
    return features;
}

struct SeenFeatures {
    unsigned singles = 0;
    U64 pairs = 0;

    int record(unsigned features) {
        U64 combinations = 0;
        for (int i = 0; i < FEATURE_COUNT; ++i) {
            if (features & (1U << i)) {
                combinations |= U64(features & ((1U << i) - 1)) << (i * FEATURE_COUNT);
            }
        }
        const int priority = (features & ~singles) ? 2 : (combinations & ~pairs) ? 1 : 0;
        singles |= features;
        pairs |= combinations;
        return priority;
    }
};

struct ProbeNode {
    Moves move;
    size_t parent;
    int depth;
    int score;
    size_t first_child = 0;
    size_t end_child = 0;
};

struct FrontierEntry {
    size_t index;
    int novelty;
    int score;

    bool operator<(const FrontierEntry &other) const {
        if (novelty != other.novelty) {return novelty < other.novelty;}
        if (score != other.score) {return score < other.score;}
        return index > other.index;
    }
};
}

std::optional<Engine::ReplyHint> Engine::find_probe_reply(Board &board, Moves root_move,
                                                          Moves expected_reply, uint64_t budget,
                                                          int64_t deadline) {
    const uint64_t start_nodes = nodes;
    const auto out_of_budget = [&] {
        return check_limits() || nodes - start_nodes >= budget || elapsed_clock_time() >= deadline;
    };
    const int target = board.turn;
    board.push(root_move);

    const bool use_novelty = active_limits.probe == SearchProbe::Width;
    SeenFeatures seen[2];
    if (use_novelty) {
        const unsigned baseline = tactical_features(board, target);
        seen[WHITE].record(baseline);
        seen[BLACK].record(baseline);
    }

    vector<ProbeNode> tree = {{Moves(), 0, 0, 0}};
    tree.reserve(budget + 1);
    priority_queue<FrontierEntry> frontier;
    frontier.push({0, 0, tree[0].score});
    int deepest = 0;
    while (!frontier.empty() && !out_of_budget()) {
        const size_t current = frontier.top().index;
        frontier.pop();
        std::array<Moves, PROBE_DEPTH> path;
        const int depth = tree[current].depth;
        for (size_t index = current; index != 0; index = tree[index].parent) {
            path[tree[index].depth - 1] = tree[index].move;
        }
        for (int i = 0; i < depth; ++i) {board.push(path[i]);}

        const size_t first_child = tree.size();
        bool complete = true;
        for (const Moves &move : board.generate_psuedolegal_moves()) {
            if (out_of_budget()) {
                complete = false;
                break;
            }
            board.push(move);
            if (board.in_check(board.turn ^ 1)) {
                board.pop();
                continue;
            }
            ++nodes;
            const int child_depth = depth + 1;
            deepest = max(deepest, child_depth);
            const bool no_legal_moves = !board.has_legal_move();
            const bool terminal = no_legal_moves || can_claim_draw(board) || is_insufficient(board);
            const bool mate = no_legal_moves && board.in_check(board.turn);
            const int score = mate ? (board.turn == target ? MATE_V - child_depth : child_depth - MATE_V)
                                  : terminal ? DRAW_V
                                             : (board.turn == target ? -1 : 1) * evaluation(board);
            const size_t index = tree.size();
            tree.push_back({move, current, child_depth, score});
            if (child_depth < PROBE_DEPTH && !terminal) {
                const int novelty = use_novelty ? seen[board.turn].record(tactical_features(board, target)) : 0;
                frontier.push({index, novelty, score});
            }
            board.pop();
        }
        for (int i = 0; i < depth; ++i) {board.pop();}
        if (!complete) {break;}

        tree[current].first_child = first_child;
        tree[current].end_child = tree.size();
        // Back up only completed sets of replies, including the target's defenses.
        for (size_t index = current;; index = tree[index].parent) {
            ProbeNode &node = tree[index];
            if (node.first_child == node.end_child) {
                node.score = DRAW_V;
            } else {
                int score = tree[node.first_child].score;
                for (size_t child = node.first_child + 1; child < node.end_child; ++child) {
                    score = node.depth % 2 == 0 ? max(score, tree[child].score) : min(score, tree[child].score);
                }
                node.score = score;
            }
            if (index == 0) {break;}
        }
    }
    board.pop();

    Moves reply;
    if (!check_limits()) {
        for (size_t index = tree[0].first_child; index < tree[0].end_child; ++index) {
            if (tree[index].score == tree[0].score) {
                reply = tree[index].move;
                if (reply == expected_reply) {break;}
            }
        }
    }
    if (reply == expected_reply) {reply = Moves();}
    send_uci("info string search probe " + to_uci(root_move) + " " +
             (reply.from_square == NO_SQ ? "none" : to_uci(reply)) +
             " nodes " + to_string(nodes - start_nodes) + " depth " + to_string(deepest));
    if (reply.from_square == NO_SQ) {return std::nullopt;}
    return ReplyHint{root_move, reply};
}
