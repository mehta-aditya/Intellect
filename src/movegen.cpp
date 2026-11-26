#include "attacks.hpp"

constexpr int CASTLING_SQUARES[2][2][3] = {{{60, 61, 62}, {60, 59, 58}}, {{4, 5, 6}, {4, 3, 2}}};

namespace {
U64 pawn_push_targets(U64 pawns, int side, U64 occupied) {
  return (side == WHITE ? pawns >> 8 : pawns << 8) & ~occupied;
}

void add_promotions(vector<Moves> &moves, int from, int to, int flag) {
  for (int piece : {QUEEN_I, ROOK_I, KNIGHT_I, BISHOP_I}) {
    moves.emplace_back(from, to, PAWN_I, flag, piece);
  }
}
}

//Check if the square is attacked (useful for checking for checks)
bool Board::is_square_attacked(int square, int color) const {
  return is_square_attacked(square, color, piece_co[WHITE] | piece_co[BLACK], EMPTY_BB);
}

bool Board::is_square_attacked(int square, int color, U64 blockers, U64 removed_pawn) const {
  U64 attack_board;
  int opp_col = color^1;
  //diag attacks
  attack_board = Attacks::get_diag_attacks(square, blockers);
  if (attack_board & (piece_boards[opp_col][BISHOP_I] | piece_boards[opp_col][QUEEN_I])) {
    return true;
  }
  //line attacks
  attack_board = Attacks::get_line_attacks(square, blockers);
  if (attack_board & (piece_boards[opp_col][ROOK_I] | piece_boards[opp_col][QUEEN_I])) {
    return true;
  }
  //knight attacks
  attack_board = Attacks::KNIGHT_ATTACKS[square];
  if (attack_board & piece_boards[opp_col][KNIGHT_I]) {
    return true;
  }
  //pawn attacks
  attack_board = Attacks::PAWN_ATTACKS[color][square];
  if (attack_board & piece_boards[opp_col][PAWN_I] & ~removed_pawn) {
    return true;
  }

  //king attacks
  attack_board = Attacks::KING_ATTACKS[square];
  if (attack_board & piece_boards[opp_col][KING_I]) {
    return true;
  }

  return false;
}
//gets all the pieces that are attacking a specific square
U64 Board::attackers_to(int square, int color, U64 blockers) {
  int opp_col = color^1;

  //pawn attacks
  U64 attack_board = Attacks::PAWN_ATTACKS[opp_col][square] & piece_boards[color][PAWN_I];

  //knight attacks
  attack_board |= Attacks::KNIGHT_ATTACKS[square] & piece_boards[color][KNIGHT_I];

  //king attacks
  attack_board |= Attacks::KING_ATTACKS[square] & piece_boards[color][KING_I];

  //diag attacks
  attack_board |= Attacks::get_diag_attacks(square, blockers) & (piece_boards[color][BISHOP_I] | piece_boards[color][QUEEN_I]);

  //line attacks
  attack_board |= Attacks::get_line_attacks(square, blockers) & (piece_boards[color][ROOK_I] | piece_boards[color][QUEEN_I]);

  return attack_board;
}
//returns number of moves at the square for that specific piece (except pawn)
//used for mobility calculations
U64 Board::attackers_from(int square, int color, int piece) {
  U64 moves_board = EMPTY_BB;
  switch(piece) {
    case KNIGHT_I:
      moves_board = Attacks::KNIGHT_ATTACKS[square];
      BITMASK_CLEAR(moves_board, piece_co[color]);
      return moves_board;
    case BISHOP_I:
      moves_board = Attacks::get_diag_attacks(square, piece_co[color]|piece_co[color^1]);
      BITMASK_CLEAR(moves_board, piece_co[color]);
      return moves_board;      
    case ROOK_I:
      moves_board = Attacks::get_line_attacks(square, piece_co[color]|piece_co[color^1]);
      BITMASK_CLEAR(moves_board, piece_co[color]);
      return moves_board;  
    case QUEEN_I:
      moves_board = Attacks::get_queen_attacks(square, piece_co[color]|piece_co[color^1]);
      BITMASK_CLEAR(moves_board, piece_co[color]);
      return moves_board;  
    case KING_I:
      moves_board = Attacks::KING_ATTACKS[square];
      BITMASK_CLEAR(moves_board, piece_co[color]);
      return moves_board;  
    case PAWN_I:
      moves_board = Attacks::PAWN_ATTACKS[color][square];
      return moves_board;
    default:
      return 0;
  }

}

void Board::generate_castling_moves(vector<Moves>& move_list){
  U64 blockers = piece_co[turn] | piece_co[turn^1];
  //If the turn is white
  if (castling_rights[turn][KINGSIDE_I]) {
    //Check if pieces in between are clear and castling is allowed
    if (!(CASTLING_BB[turn][KINGSIDE_I] & blockers)) {
      if (!is_square_attacked(CASTLING_SQUARES[turn][KINGSIDE_I][0], turn) && !is_square_attacked(CASTLING_SQUARES[turn][KINGSIDE_I][1], turn) && !is_square_attacked(CASTLING_SQUARES[turn][KINGSIDE_I][2], turn)) {
        move_list.push_back(Moves(CASTLING_SQUARES[turn][KINGSIDE_I][0], CASTLING_SQUARES[turn][KINGSIDE_I][2], KING_I, KS_F));
      }
    }
  }
  if (castling_rights[turn][QUEENSIDE_I]) {
    //Check if pieces in between are clear and castling is allowed
    if (!(CASTLING_BB[turn][QUEENSIDE_I] & blockers)) {
      if (!is_square_attacked(CASTLING_SQUARES[turn][QUEENSIDE_I][0], turn) && !is_square_attacked(CASTLING_SQUARES[turn][QUEENSIDE_I][1], turn) && !is_square_attacked(CASTLING_SQUARES[turn][QUEENSIDE_I][2], turn)) {
        move_list.push_back(Moves(CASTLING_SQUARES[turn][QUEENSIDE_I][0], CASTLING_SQUARES[turn][QUEENSIDE_I][2], KING_I, QS_F));
      }
    }
  }
}
void Board::generate_piece_quiets(vector<Moves>& move_list){
  int from_square, to_square;
  U64 piece_board;
  const U64 blockers = piece_co[WHITE] | piece_co[BLACK];
  const int pawn_shift = turn == WHITE ? 8 : -8;
  U64 attack_board = pawn_push_targets(piece_boards[turn][PAWN_I], turn, blockers);
  U64 double_attack_board = pawn_push_targets(attack_board, turn, blockers) &
      (turn == WHITE ? RANK_4 : RANK_5);
  
  //single pawn push
  while (attack_board) {
    to_square = pop_lsb(&attack_board);
    from_square = to_square + pawn_shift;
    //promotion
    if ((to_square >= 56) || (to_square <= 7)) {
      add_promotions(move_list, from_square, to_square, PROMOTE_F);
    }
    else {
      move_list.push_back(Moves(from_square, to_square, PAWN_I));
    }
  }
  //double pawn push 
  while (double_attack_board) {
    to_square = pop_lsb(&double_attack_board);
    from_square = to_square + 2 * pawn_shift;
    move_list.push_back(Moves(from_square, to_square, PAWN_I, DOUBLE_PAWN_F));
  }

  //knight moves 
  piece_board = piece_boards[turn][KNIGHT_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::KNIGHT_ATTACKS[from_square];
    BITMASK_CLEAR(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, KNIGHT_I));
    }
  }
  //bishop moves
  piece_board = piece_boards[turn][BISHOP_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_diag_attacks(from_square, blockers);
    BITMASK_CLEAR(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, BISHOP_I));
    }
  }
  //rook moves
  piece_board = piece_boards[turn][ROOK_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_line_attacks(from_square, blockers);
    BITMASK_CLEAR(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, ROOK_I));
    }
  }
  //queen moves
  piece_board = piece_boards[turn][QUEEN_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_queen_attacks(from_square, blockers);
    BITMASK_CLEAR(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, QUEEN_I));
    }
  }
  //king moves 
  piece_board = piece_boards[turn][KING_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::KING_ATTACKS[from_square];
    BITMASK_CLEAR(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, KING_I));
    }
  }
}
void Board::generate_piece_captures(vector<Moves>& move_list){
  int from_square, to_square;
  int opp_col = turn ^ 1;
  U64 piece_board, attack_board;
  U64 both_blockers = piece_co[turn] | piece_co[opp_col];
  U64 blockers = piece_co[opp_col];
  
  //pawn captures 
  piece_board = piece_boards[turn][PAWN_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::PAWN_ATTACKS[turn][from_square];
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      //promotion
      if ((to_square >= 56) || (to_square <= 7)) {
        add_promotions(move_list, from_square, to_square, PROMOTE_CAP_F);
      }
      else {
        move_list.push_back(Moves(from_square, to_square, PAWN_I, CAPTURE_F));
      }
    }
    //en passant!
    if (ep_square != NO_SQ) {
      attack_board = Attacks::PAWN_ATTACKS[turn][from_square] & SQUARES_BB[ep_square];
      if (attack_board) {
        int to_square = pop_lsb(&attack_board);
        move_list.push_back(Moves(from_square, to_square, PAWN_I, EN_PASSANT_F));
      }
    }
  }
  //knight captures 
  piece_board = piece_boards[turn][KNIGHT_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::KNIGHT_ATTACKS[from_square];
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, KNIGHT_I, CAPTURE_F));
    }
  }
  //bishop captures
  piece_board = piece_boards[turn][BISHOP_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_diag_attacks(from_square, both_blockers);
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, BISHOP_I, CAPTURE_F));
    }
  }
  //rook captures
  piece_board = piece_boards[turn][ROOK_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_line_attacks(from_square, both_blockers);
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, ROOK_I, CAPTURE_F));
    }
  }
  //queen captures
  piece_board = piece_boards[turn][QUEEN_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::get_queen_attacks(from_square, both_blockers);
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, QUEEN_I, CAPTURE_F));
    }
  }
  //king captures 
  piece_board = piece_boards[turn][KING_I];
  while(piece_board) {
    from_square = pop_lsb(&piece_board);
    attack_board = Attacks::KING_ATTACKS[from_square];
    BITMASK_INTERSECT(attack_board, blockers);
    while (attack_board) {
      to_square = pop_lsb(&attack_board);
      move_list.push_back(Moves(from_square, to_square, KING_I, CAPTURE_F));
    }
  }
}

vector<Moves> Board::generate_psuedolegal_moves(){
  vector<Moves> move_list;
  generate_psuedolegal_moves(move_list);
  return move_list;
}

void Board::generate_psuedolegal_moves(vector<Moves> &moves) {
  moves.clear();
  moves.reserve(MOVE_LIST_RESERVE);
  generate_piece_captures(moves);
  generate_castling_moves(moves);
  generate_piece_quiets(moves);
}

vector<Moves> Board::generate_tactical_moves() {
  vector<Moves> moves;
  moves.reserve(32);
  generate_piece_captures(moves);
  const U64 occupied = piece_co[WHITE] | piece_co[BLACK];
  const int pawn_shift = turn == WHITE ? 8 : -8;
  U64 promotions = pawn_push_targets(piece_boards[turn][PAWN_I], turn, occupied) &
      (turn == WHITE ? RANK_8 : RANK_1);
  while (promotions) {
    const int to = pop_lsb(&promotions);
    add_promotions(moves, to + pawn_shift, to, PROMOTE_F);
  }
  return moves;
}

bool Board::has_legal_move() {
  const U64 king = piece_boards[turn][KING_I];
  const int king_square = get_lsb(king);
  const U64 occupied = piece_co[WHITE] | piece_co[BLACK];

  // Prove most positions have a legal move with a quiet king move or pawn push.
  // These moves leave the enemy piece bitboards intact, so only occupancy changes.
  U64 king_targets = Attacks::KING_ATTACKS[king_square] & ~occupied;
  while (king_targets) {
    const int to = pop_lsb(&king_targets);
    const U64 after_move = (occupied ^ king) | SQUARES_BB[to];
    if (!is_square_attacked(to, turn, after_move, EMPTY_BB)) {return true;}
  }

  const int pawn_shift = turn == WHITE ? 8 : -8;
  U64 pawn_targets = pawn_push_targets(piece_boards[turn][PAWN_I], turn, occupied);
  while (pawn_targets) {
    const int to = pop_lsb(&pawn_targets);
    const U64 after_push = occupied ^ SQUARES_BB[to + pawn_shift] ^ SQUARES_BB[to];
    if (!is_square_attacked(king_square, turn, after_push, EMPTY_BB)) {return true;}
  }

  return has_legal_move(generate_psuedolegal_moves());
}

bool Board::has_legal_move(const vector<Moves> &moves) {
  for (const Moves &move : moves) {
    push(move);
    bool legal = !in_check(turn ^ 1);
    pop();
    if (legal) {return true;}
  }
  return false;
}
