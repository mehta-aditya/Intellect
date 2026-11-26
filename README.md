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

## Experimental rank-8 evaluation

Set the UCI `Eval File` option to `models/fm8-hybrid.txt` to try the hybrid evaluator. Use an absolute path if the GUI starts the engine outside the project directory. Set the option to `<empty>` to use the classic evaluator by itself.

The hybrid keeps the full classic evaluation and adds a learned piece-pair correction capped at 120 centipawns. Piece changes maintain two small accumulators for the color perspectives. The earlier material-plus-pairs model is available as `models/fm8-selfplay.txt`.

`Eval Scale` sets the percentage of the learned correction to apply after the cap. It defaults to 100. At 50, the hybrid can add or subtract at most 60 centipawns. The setting applies to both weight files.

The hybrid weights were fit on 4,495 of 5,555 completed self-play games. The held-out test contains 533 games whose opening groups were excluded from training and validation.

To train a new hybrid weight file, install Python's `python-chess` and `torch` packages and run these commands from the project directory.

```powershell
python src/tools/train_pair_eval.py generate intellect.exe selfplay-hybrid.jsonl --games 6000 --nodes 1800 --workers 6 --seed 18836
python src/tools/train_pair_eval.py fit selfplay-hybrid.jsonl models/fm8-local.txt --engine intellect.exe --epochs 36 --workers 4
```

Build the engine before running the commands. The generator plays both colors with Intellect's classic evaluator and uses board results as training targets. It discards games that reach the ply limit without a result. The fitter adds the classic static score as a fixed base and trains the correction against the game outcome. It reserves separate opening groups for validation and testing.

The alternative trainer uses a short-horizon version of [TDLeaf](https://arxiv.org/abs/cs/9901001). Intellect records the leaf of its principal variation after each search. The trainer predicts a weighted average of the next four leaf values, with more weight on nearby leaves. It skips windows with a material change, missing leaf, check, or reported mate. Game results only determine when to stop recording.

```powershell
python src/tools/train_pair_eval.py generate-td intellect.exe pv-leaves.jsonl --games 2400 --nodes 1800 --workers 6 --seed 41202
python src/tools/train_pair_eval.py fit-td pv-leaves.jsonl models/fm8-td.txt --engine intellect.exe --scale 25 --workers 4
```

The fitter keeps the classic evaluator as its base and periodically refreshes targets from a lagged copy of its own learned weights. It reserves disjoint opening groups for validation and testing. To reproduce the fit's eval in play, load the output as `Eval File` and set `Eval Scale` to the fit's `--scale`.

The first `fm8-td.txt` model used 85,364 training sequences from 1,943 trajectories. Its correction was trained at 25% scale.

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
