#include "uci.hpp"
#include "protocol.hpp"
#include <limits>

namespace UCI {
    Board board;
    Engine engine = Engine();
    thread go_thread;

    void finish_search() {
        engine.halt();
        if (go_thread.joinable()) {go_thread.join();}
    }
}
int UCI::perft(int depth){ 
  int nodes = 0;
  if (engine.stop) {return 0;}

  if (depth == 0) {return 1;}

  vector<Moves> moves = board.generate_psuedolegal_moves();
  for (Moves &move : moves) {
    board.push(move);
    if (!board.in_check(board.turn^1)) {
        nodes += perft(depth - 1);
    }
    board.pop();
  }
  return nodes;
}

void UCI::divide(int depth) {
  int nodes = 0, n = 0;

  if (depth == 0) {return;}

  vector<Moves> moves = board.generate_psuedolegal_moves();
  for (Moves &move : moves) {
    board.push(move);
    if (!board.in_check(board.turn^1)) {
      n = perft(depth - 1);
      cout << to_uci(move) << ":" << n << endl;
      nodes += n;
    }
    board.pop();
  }
    cout << endl;
    cout << "Nodes searched: " << nodes << endl << endl;
}

//change a uci string to a move
Moves UCI::to_move(string &uci_move) {
    //only for promotions; make the promotion piece lowercase
    if (uci_move.length() == 5){
      uci_move[4] = char(tolower(uci_move[4])); 
    }
    //search legal moves for same move
    vector<Moves> moves = board.generate_psuedolegal_moves();
    for (Moves &move : moves){
        if (uci_move == to_uci(move)){
          board.push(move);
          bool legal = !board.in_check(board.turn^1);
          board.pop();
          if (legal) {return move;}
        }
    }
    return Moves();
}

//position command
void UCI::set_position(string str) {
    stringstream is(str);
    string cin_part;
    is >> cin_part; //skip position key
    is >> cin_part;
    //set to starting position
    if (cin_part == "startpos") {
        board.set_fen(STARTING_FEN);
        is >> cin_part; //skip the moves part
    }
    //set to a specific fen
    else if (cin_part == "fen") {
        string fen;
        //go through the the fen list until we run out or hit "moves" part of string
        while (is >> cin_part && cin_part != "moves") {
            fen += cin_part + " ";
        }
        board.set_fen(fen);
    }
    //parse through the other moves
    while (is >> cin_part) {
        Moves move = to_move(cin_part);
        if (move.from_square == NO_SQ) {
            send_uci("info string Invalid position move: " + cin_part);
            break;
        }
        board.push(move);
    }
}
//go command
void UCI::go(string str) {
    finish_search();
    EngineLimits limits = EngineLimits();
    string cin_part;
    stringstream is(str);

    int perft_depth = -1;
    vector<string> tokens;
    while (is >> cin_part) {tokens.push_back(cin_part);}
    const vector<string> keywords = {"go", "searchmoves", "ponder", "wtime", "btime", "winc", "binc",
        "movestogo", "depth", "nodes", "mate", "movetime", "infinite", "perft"};
    for (size_t index = 1; index < tokens.size(); index++) {
        cin_part = tokens[index];
        if (cin_part == "searchmoves") {
            limits.restrict_moves = true;
            while (index+1 < tokens.size() && find(keywords.begin(), keywords.end(), tokens[index+1]) == keywords.end()) {
                Moves move = to_move(tokens[++index]);
                if (move.from_square != NO_SQ) {limits.search_moves.push_back(move);}
            }
        }
        else if (cin_part == "infinite") {limits.infinite = true;}
        else if (cin_part == "ponder") {limits.ponder = true;}
        else if (index+1 < tokens.size() && find(keywords.begin(), keywords.end(), cin_part) != keywords.end()) {
            istringstream number(tokens[index+1]);
            int64_t value;
            if (!(number >> value) || value < 0 || !number.eof()) {continue;}
            index++;
            if (cin_part == "nodes") {limits.nodes = static_cast<uint64_t>(value); continue;}
            int bounded = static_cast<int>(min<int64_t>(value, numeric_limits<int>::max()));
            if (cin_part == "wtime") {limits.co_time[WHITE] = bounded;}
            else if (cin_part == "btime") {limits.co_time[BLACK] = bounded;}
            else if (cin_part == "winc") {limits.co_inc[WHITE] = bounded;}
            else if (cin_part == "binc") {limits.co_inc[BLACK] = bounded;}
            else if (cin_part == "movestogo") {limits.moves_to_go = bounded;}
            else if (cin_part == "depth") {limits.depth = bounded;}
            else if (cin_part == "mate") {limits.mate = bounded;}
            else if (cin_part == "movetime") {limits.move_time = bounded;}
            else if (cin_part == "perft") {perft_depth = min(bounded, MAX_DEPTH-1);}
        }
    }
    engine.prepare_search(limits);
    go_thread = thread([limits, perft_depth]() mutable {
        if (perft_depth < 0) {
            engine.search(board, limits);
        }
        else {
            auto start_time = steady_clock::now();
            send_uci(to_string(perft(perft_depth)));
            auto elapsed_time = duration_cast<milliseconds>(steady_clock::now() - start_time).count();
            send_uci("time " + to_string(elapsed_time));
        }
    });
}

//start uci engine
void UCI::init() {
    engine.reset();
    engine.init_eval();
    string cin_line,cin_part;
    board.set_fen(STARTING_FEN);

    while (getline(cin, cin_line)) {
        istringstream is(cin_line);
        const vector<string> commands = {"uci", "isready", "position", "go", "stop", "ponderhit",
            "ucinewgame", "quit", "render", "setoption", "debug", "register"};
        while (is >> cin_part && find(commands.begin(), commands.end(), cin_part) == commands.end()) {}
        if (find(commands.begin(), commands.end(), cin_part) == commands.end() || !is) {continue;}
        string arguments;
        getline(is, arguments);
        string command_line = cin_part + arguments;
        //quit uci
        if (cin_part == "quit") {
            break;
        }
        //stop search
        else if (cin_part == "stop") {
            engine.halt();
        }
        else if (cin_part == "ponderhit") {
            engine.ponderhit();
        }

        //identifying info
        if (cin_part == "uci") {
            send_uci("id name Intellect " + ENGINE_VER);
            send_uci("id author Aditya Mehta");
            //add options here
            send_uci("uciok");
        }
        //reply to gui command
        else if (cin_part == "isready") { 
            send_uci("readyok");
        }
        else if (cin_part == "ucinewgame") {
            finish_search();
            engine.reset();
            board.set_fen(STARTING_FEN);
        }
        else if (cin_part == "position") {
            finish_search();
            engine.reset();
            set_position(command_line);
        }
        else if (cin_part == "go") {
            go(command_line);
        }
        //for debugging
        else if (cin_part == "render") {
            finish_search();
            board.render();
        }
        //setoption commands
    }
    finish_search();
}
