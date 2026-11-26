#include "attacks.hpp"
#include "uci.hpp"
#include "eval.hpp"
#include "tools/misc.hpp"
#include <string_view>

int main(int argc, char **argv){
  Attacks::init();

  if (argc == 2 && std::string_view(argv[1]) == "--classic-eval-stream") {
    std::ios_base::sync_with_stdio(false);
    std::cin.tie(nullptr);
    UCI::engine.init_eval();
    Board position;
    std::string fen;
    std::cout << "INTELLECT_CLASSIC_V1\n";
    while (std::getline(std::cin, fen)) {
      if (!position.set_fen(fen)) {
        std::cerr << "Invalid FEN in evaluation stream: " << fen << '\n';
        return 1;
      }
      std::cout << UCI::engine.evaluation(position) << '\n';
    }
    return std::cin.bad() ? 1 : 0;
  }

  // Tuner::tune(3600);
  
  UCI::init();

  return 0;
}

