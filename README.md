# Intellect
A UCI compliant C++ Chess Engine
Not rated on CCRL but this version would be around 2200 CCRL based on my testing. 
This is an extremely strong chess engine capable of defeating many strong human players and has been tested against a US National Master chess player. 

## Running with a chess GUI

Build with `mingw32-make` on Windows using MinGW-w64, then select `intellect.exe` as a UCI engine in your GUI.

The interface accepts starting positions and FENs with move lists, clock controls, `movetime`, `depth`, `nodes`, `mate`, and `searchmoves`. Infinite analysis waits for `stop`; pondering waits for `ponderhit` or `stop`. An interrupted search returns a legal move when one is available, including when stopped before its first iteration finishes.

With game clocks, Intellect can stop early when its best move and score are stable. A late best-move change with a falling score can spend a bounded reserve. Explicit search limits retain their usual behavior.

`go perft <depth>` and `render` are console diagnostics, not standard UCI commands.

The UCI `Hash` option controls the transposition table size in MB. It defaults to 16 and accepts values from 1 to 1024. Setting it allocates an empty table at the requested size.

`setoption name Search Probe value width` enables an experimental bounded search for overlooked replies to the current best move. `value evaluation` runs the same probe ordered by static evaluation for comparison. The default is `off`. The probe runs during an eligible clocked or node-limited search and feeds a reply into the next regular search iteration.

Run the engine and UCI regression tests with `mingw32-make test`. The UCI tests use Python 3.

Run `python tests/tactical_losses.py intellect.exe` to replay positions from the calibration losses at 25,000 and 150,000 nodes. Pass `--nodes` to set other budgets. The report shows agreement with Stockfish 11's reference moves and how often Intellect repeats the move it played in the loss.

## Features
### Board Representation
* Plain Magic Bitboards
* Psuedolegal Move Generation
* Supports Castling, Promotion and En Passant
* 50 Move Rule and 3 Fold Repetition

### Search
* Alpha Beta Negamax Algorithm with PVS Search
* Iterative Deepening with Aspiration Windows
* Quiesce Search
**Search Efficiency**
* Transposition Tables
* Internal Iterative Deepening Reductions
* Reverse Futility Pruning/Static Null Move Pruning
* Null Move Pruning
* Razoring
* History Heuristics
* MVV LVA Move Ordering
* Late Move Pruning (Disabled)
* Futility Pruning (Disabled)
* Late Move Reductions
* Delta Pruning in Quiesce Search
* SEE Pruning in Quiesce Search

### Evaluation
* Tapered Evaluation
* Middlegame and Endgame Piece Square Tables
* Passed Pawn Bonus
* Mobility
* Basic Pawn Structure (Passed Pawns, Doubled Pawns, Isolated Pawns)
* Basic King Safety

## Future Improvements
There are still many improvements that I would like to make including: 
* NNUE Evaluation
* Search Parameter Tuning 
* Speeding Up Board Representation
