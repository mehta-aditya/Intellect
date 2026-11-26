#include "uci.hpp"
#include "protocol.hpp"
#include <cctype>
#include <fstream>
#include <limits>
#include <memory>
#include <new>

namespace UCI {
    Board board;
    Engine engine = Engine();
    thread go_thread;
    SearchProbe search_probe = SearchProbe::Off;
    std::unique_ptr<PairEval::Model> pair_model;
    int eval_scale = PairEval::FullCorrection;

    void finish_search() {
        engine.halt();
        if (go_thread.joinable()) {go_thread.join();}
    }
}
uint64_t UCI::perft(int depth){
  uint64_t nodes = 0;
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
  uint64_t nodes = 0;

  if (depth == 0) {return;}

  vector<Moves> moves = board.generate_psuedolegal_moves();
  for (Moves &move : moves) {
    board.push(move);
    if (!board.in_check(board.turn^1)) {
      const uint64_t n = perft(depth - 1);
      cout << to_uci(move) << ":" << n << endl;
      nodes += n;
    }
    board.pop();
  }
    cout << endl;
    cout << "Nodes searched: " << nodes << endl << endl;
}

//change a uci string to a move
Moves UCI::to_move(Board &position, string uci_move) {
    //only for promotions; make the promotion piece lowercase
    if (uci_move.length() == 5){
      uci_move[4] = char(tolower(static_cast<unsigned char>(uci_move[4])));
    }
    //search legal moves for same move
    vector<Moves> moves = position.generate_psuedolegal_moves();
    for (Moves &move : moves){
        if (uci_move == to_uci(move)){
          position.push(move);
          bool legal = !position.in_check(position.turn^1);
          position.pop();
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
    is >> cin_part; //position type
    string fen;
    if (cin_part == "startpos") {
        fen = STARTING_FEN;
        if (is >> cin_part && cin_part != "moves") {
            send_uci("info string Invalid position command");
            return;
        }
    }
    else if (cin_part == "fen") {
        while (is >> cin_part && cin_part != "moves") {
            fen += cin_part + " ";
        }
    }

    Board position;
    if (!position.set_fen(fen)) {
        send_uci("info string Invalid position FEN");
        return;
    }
    while (is >> cin_part) {
        Moves move = to_move(position, cin_part);
        if (move.from_square == NO_SQ) {
            send_uci("info string Invalid position move: " + cin_part);
            return;
        }
        position.push(move);
    }
    position.set_pair_model(pair_model.get());
    board = std::move(position);
}
//go command
void UCI::go(string str) {
    finish_search();
    EngineLimits limits = EngineLimits();
    limits.probe = search_probe;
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
                Moves move = to_move(board, tokens[++index]);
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
            send_uci("option name Hash type spin default " + to_string(DEFAULT_TT_MB) +
                     " min 1 max " + to_string(MAX_TT_MB));
            send_uci("option name Search Probe type combo default off var off var width var evaluation");
            send_uci("option name Eval File type string default <empty>");
            send_uci("option name Eval Scale type spin default 100 min 0 max 100");
            send_uci("uciok");
        }
        //reply to gui command
        else if (cin_part == "isready") { 
            send_uci("readyok");
        }
        else if (cin_part == "setoption") {
            istringstream option(arguments);
            string token, name, mode;
            const auto lowercase = [](unsigned char c) {return static_cast<char>(tolower(c));};
            if (!(option >> token)) {continue;}
            transform(token.begin(), token.end(), token.begin(), lowercase);
            if (token != "name") {continue;}
            while (option >> token) {
                transform(token.begin(), token.end(), token.begin(), lowercase);
                if (token == "value") {break;}
                if (!name.empty()) {name += ' ';}
                name += token;
            }
            if (token != "value") {continue;}
            getline(option >> ws, mode);
            if (const auto last = mode.find_last_not_of(" \t\r"); last != string::npos) {
                mode.resize(last + 1);
            }
            if (name == "search probe") {
                transform(mode.begin(), mode.end(), mode.begin(), lowercase);
                if (mode == "off") {search_probe = SearchProbe::Off;}
                else if (mode == "width") {search_probe = SearchProbe::Width;}
                else if (mode == "evaluation") {search_probe = SearchProbe::Evaluation;}
            }
            else if (name == "eval file") {
                std::unique_ptr<PairEval::Model> loaded;
                if (!mode.empty() && mode != "<empty>") {
                    ifstream file(mode);
                    loaded = std::make_unique<PairEval::Model>();
                    if (!loaded->load(file)) {
                        send_uci("info string Could not load Intellect FM8 weights from " + mode);
                        continue;
                    }
                    loaded->correction_percent = eval_scale;
                }
                finish_search();
                board.set_pair_model(loaded.get());
                pair_model = std::move(loaded);
                engine.new_game();
            }
            else if (name == "eval scale") {
                istringstream number(mode);
                int percent;
                if (!(number >> percent) || !number.eof() || percent < 0 || percent > PairEval::FullCorrection) {
                    send_uci("info string Eval Scale must be an integer from 0 to 100");
                    continue;
                }
                if (percent == eval_scale) {continue;}
                finish_search();
                eval_scale = percent;
                if (pair_model) {
                    pair_model->correction_percent = percent;
                    engine.new_game();
                }
            }
            else if (name == "hash") {
                istringstream number(mode);
                int64_t megabytes;
                if (!(number >> megabytes) || !number.eof() ||
                    megabytes < 1 || megabytes > static_cast<int64_t>(MAX_TT_MB)) {
                    send_uci("info string Hash must be an integer from 1 to " + to_string(MAX_TT_MB));
                    continue;
                }
                finish_search();
                try {
                    engine.resize_hash(static_cast<size_t>(megabytes));
                } catch (const std::bad_alloc &) {
                    send_uci("info string Could not allocate the requested Hash size");
                }
            }
        }
        else if (cin_part == "ucinewgame") {
            finish_search();
            engine.new_game();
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
