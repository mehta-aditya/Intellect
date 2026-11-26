#include "attacks.hpp"
#include "zobrist.hpp"
#include <charconv>
#include <string_view>

namespace {
bool parse_counter(const string &field, int minimum, int &value) {
  if (field.empty() || field.front() == '-') {return false;}
  const auto end = field.data() + field.size();
  const auto result = std::from_chars(field.data(), end, value);
  return result.ec == std::errc{} && result.ptr == end && value >= minimum;
}
}

bool Board::set_fen(const string &fen) {
  istringstream input(fen);
  string placement, side, rights, en_passant, halfmove, fullmove, extra;
  if (!(input >> placement >> side >> rights >> en_passant) || (side != "w" && side != "b")) {
    return false;
  }

  Board parsed;
  parsed.reset();
  // The tuner also uses four-field EPD positions, which omit the counters.
  int fullmove_number;
  if (input >> halfmove) {
    if (!(input >> fullmove) || (input >> extra) ||
        !parse_counter(halfmove, 0, parsed.halfmove_clock) ||
        !parse_counter(fullmove, 1, fullmove_number)) {
      return false;
    }
  }

  constexpr std::string_view pieces = "PNBRQKpnbrqk";
  int rank = 0, file = 0;
  bool previous_was_digit = false;
  for (char token : placement) {
    if (token == '/') {
      if (file != 8 || rank == 7) {return false;}
      ++rank;
      file = 0;
      previous_was_digit = false;
    } else if (token >= '1' && token <= '8') {
      if (previous_was_digit) {return false;}
      file += token - '0';
      if (file > 8) {return false;}
      previous_was_digit = true;
    } else {
      const auto index = pieces.find(token);
      if (index == std::string_view::npos || file == 8) {return false;}
      const int color = index / 6, type = index % 6;
      if (type == PAWN_I && (rank == 0 || rank == 7)) {return false;}
      const int square = rank * 8 + file++;
      SET_BIT(parsed.piece_boards[color][type], square);
      SET_BIT(parsed.piece_co[color], square);
      parsed.piece_list[color][square] = type;
      parsed.zobrist_hash ^= PIECE_ZOBRIST[color][type][square];
      previous_was_digit = false;
    }
  }
  if (rank != 7 || file != 8 ||
      Attacks::count_bits(parsed.piece_boards[WHITE][KING_I]) != 1 ||
      Attacks::count_bits(parsed.piece_boards[BLACK][KING_I]) != 1) {
    return false;
  }

  parsed.turn = side == "w" ? WHITE : BLACK;
  if (parsed.turn == BLACK) {parsed.zobrist_hash ^= TURN_ZOBRIST;}
  if (parsed.in_check(parsed.turn ^ 1)) {return false;}

  constexpr std::string_view castle_tokens = "KQkq";
  constexpr int king_squares[2] = {60, 4};
  constexpr int rook_squares[2][2] = {{63, 56}, {7, 0}};
  if (rights != "-") {
    for (char token : rights) {
      const auto index = castle_tokens.find(token);
      if (index == std::string_view::npos) {return false;}
      const int color = index / 2, castle_side = index % 2;
      if (parsed.castling_rights[color][castle_side] ||
          parsed.piece_list[color][king_squares[color]] != KING_I ||
          parsed.piece_list[color][rook_squares[color][castle_side]] != ROOK_I) {
        return false;
      }
      parsed.castling_rights[color][castle_side] = true;
      parsed.zobrist_hash ^= CASTLING_ZOBRIST[color][castle_side];
    }
  }

  if (en_passant != "-") {
    const char target_rank = parsed.turn == WHITE ? '6' : '3';
    if (en_passant.size() != 2 || en_passant[0] < 'a' || en_passant[0] > 'h' ||
        en_passant[1] != target_rank) {
      return false;
    }
    const int square = (8 - (target_rank - '0')) * 8 + en_passant[0] - 'a';
    const int pawn_shift = parsed.turn == WHITE ? 8 : -8;
    const U64 occupied = parsed.piece_co[WHITE] | parsed.piece_co[BLACK];
    if (CHECK_BIT(occupied, square) || CHECK_BIT(occupied, square - pawn_shift) ||
        parsed.piece_list[parsed.turn ^ 1][square + pawn_shift] != PAWN_I) {
      return false;
    }
    parsed.set_en_passant(square);
  }

  parsed.set_pair_model(pair_model);
  *this = std::move(parsed);
  return true;
}

void Board::set_pair_model(const PairEval::Model *model) {
    pair_model = model;
    pair_state = {};
    if (model == nullptr) {return;}
    for (int color = WHITE; color <= BLACK; ++color) {
        for (int type = PAWN_I; type <= KING_I; ++type) {
            U64 pieces = piece_boards[color][type];
            while (pieces) {
                pair_state.update<1>(*model, color, type, pop_lsb(&pieces));
            }
        }
    }
}

bool Board::is_doubled_pawn(int square, int color) const {
  return (Attacks::FILES_BB[square & 7] & piece_boards[color][PAWN_I] & ~SQUARES_BB[square]) != 0;
}


//Helper Function
void Board::render(){
  Piece render_list[64] = {Piece()};
  for (int c = WHITE; c <= BLACK; c++) {
    for (int p = PAWN_I; p <= KING_I; p++){
      for (int s = 0; s < 64; s++) {
        if (CHECK_BIT(piece_boards[c][p], s)) {
          render_list[s] = Piece(c, p);
        }
      }
    }
  }

  for (int row = 0; row < 8; row++) {
    cout << abs(row - 8) << " ";
    for (int col = 0; col < 8; col++) {
      int square = row * 8 + col;
      if (render_list[square].type == NO_PIECE){
        cout << "." << " ";
      }
      else {
        cout << FEN_PIECE_STRINGS[render_list[square].color][render_list[square].type] << " ";
      }
    }
  cout << endl;
  }
  cout << "  a b c d e f g h" << endl;
}

void Board::reset(){
  //reset all board values
  while (!position_history.empty() ){position_history.pop();}
  zobrist_history.clear();
  null_move_depth = 0;
  pair_state = {};
  turn = WHITE;
  memset(castling_rights, 0, sizeof(castling_rights));
  ep_square = NO_SQ;
  halfmove_clock = 0;
  memset(piece_boards, EMPTY_BB, sizeof(piece_boards[0][0]) * 2 * 6); 
  memset(piece_co, EMPTY_BB, sizeof(piece_co)); 
  zobrist_hash = EMPTY_BB;
  for (int c = WHITE; c <= BLACK; c++) {
    for (int s = 0; s < 64; s++) {
      piece_list[c][s] = NO_PIECE;
    }
  }

}

//Show given bitboard
void bb_rendering(U64 bitboard) {
  cout << bitboard << endl;
  cout << "" << endl;
  for (int row = 0; row < 8; row++) {
    cout << abs(row - 8) << " ";
    for (int col = 0; col < 8; col++) {
      int square = row * 8 + col;
      cout << CHECK_BIT(bitboard, square) << " ";
    }
  cout << endl;
  }
  cout << "  a b c d e f g h";
}   

